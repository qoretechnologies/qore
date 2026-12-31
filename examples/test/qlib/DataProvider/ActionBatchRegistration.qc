# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the cases of the tests ActionBatchRegistration-1.qtest to ActionBatchRegistration-4.qtest

#! Verifies batched DataProviderActionCatalog::registerActions() conversion across qlib provider modules (qore#8974)
/** 1. Walk-count bound tests for large provider modules (Katana, Instantly, Lemlist eager load; WooCommerce and
       EasyPost lazy init) confirming that batching sequential registerAction() calls bounds publication walks to a
       small constant per app.
    2. Full normalized action-record parity diff against base-captured snapshots (action-batch-snapshots.json,
       excluding framework-injected "make-api-call") verifying that every module registers the exact same
       action registration order and full normalized DataProviderActionInfo records (display_name, short_desc, desc,
       groups, mutates_state, read_only_options, billing, data_provider_info, path, path_vars, output_type, and every
       option attribute such as type, required, preselected, default_value, allowed_values, ref_data, loc, sensitive,
       has_dependents, on_change, depends_on, desc) as before.  ActionRequestFields-1.qtest checks that each module
       that registers actions has a snapshot.
    3. Augmented option metadata regression checks on nested-opts actions.
    4. Lazy-callback duplicate action behaviour check: sequential registerAction() inside registerLazyAppActions()
       replaced a same-name action, whereas batched registerActions() rejects duplicates with ACTION-ERROR
       (all-or-nothing, registering neither earlier distinct actions nor the duplicate).

    Each part loads only some of the modules, as all of them in one process need too much memory.

    To refresh action-batch-snapshots.json after an intentional action/option change in a covered provider module, run
    all parts one after the other with QORE_UPDATE_ACTION_SNAPSHOTS=1; each one renews its own modules and keeps the
    others.  A new module is added to the file with its application and no actions first, ex:
    "MyDataProvider": {"MyApp": {}}.
*/
class ActionBatchRegistrationBase inherits QUnit::Test {
    public {
        #! The actions of modules that add them to the application of another module, which can be loaded as well
        const OwnActions = {
            "FilePoller": ("file-received",),
            "FtpPoller": ("ftp-file-event",),
        };

        #! The number of parts; each one has a file ActionBatchRegistration-<number>.qtest
        const Parts = 4;

        #! The modules that the other cases load as well; they are in part 1, which has these cases
        const FirstModules = ("BaseLinkerDataProvider", "EasyPostDataProvider", "InstantlyDataProvider",
            "KatanaDataProvider", "LemlistDataProvider", "WooCommerceDataProvider");
    }

    private {
        string snap_path;
        hash<string, auto> snapshots;
        int part;
    }

    #! Runs one part of the cases
    /** @param name the name of the test
        @param part the part, from 1 to @ref Parts
    */
    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        snap_path = get_script_dir() + DirSep + "action-batch-snapshots.json";
        snapshots = parse_json(ReadOnlyFile::readTextFile(snap_path));

        # Run walk-count bounds BEFORE parityTest() loads the modules into this process
        if (part == 1) {
            addTestCase("walk-count bounds for large batched provider modules", \walkCountBoundsTest());
        }
        addTestCase("each module is in one part", \partsTest());
        addTestCase("exact full action records and registration order parity per converted module", \parityTest());
        if (part == 1) {
            addTestCase("augmented option metadata preserved in nested opts blocks", \augmentedOptionsTest());
            addTestCase("duplicate action inside lazy callback: sequential replaces vs batch throws",
                \lazyDuplicateBatchActionTest());
        }
        set_return_value(main());
    }

    #! Returns the modules of a part
    private list<string> getModules(int number) {
        list<string> others = select sort(keys snapshots), !inlist($1, FirstModules);
        # part 1 gets one of ten, as its own modules are large; the other parts share the rest
        if (number == 1) {
            return sort(FirstModules + (select others, !($# % 10)));
        }
        return select others, $# % 10 && $# % 10 % (Parts - 1) == number - 2;
    }

    partsTest() {
        list<string> all = ();
        foreach int number in (xrange(1, Parts + 1)) {
            list<string> modules = getModules(number);
            assertGt(15, modules.size(), sprintf("part %d", number));
            assertTrue(is_file(sprintf("%s%sActionBatchRegistration-%d.qtest", get_script_dir(), DirSep, number)),
                sprintf("the test of part %d", number));
            all += modules;
        }
        assertEq(sort(keys snapshots), sort(all));

        # every configured key in ProjectedAbsentActionOptions and ExclusiveWithOneWayExceptions must match a real
        # module/app/action in the complete snapshots so a misspelled key cannot silently pass
        foreach string k in (keys ProjectedAbsentActionOptions) {
            list<string> p = k.split("/");
            assertEq(3, p.size(), sprintf("ProjectedAbsentActionOptions key format: %y", k));
            assertTrue(exists snapshots{p[0]}{p[1]}.actions{p[2]},
                sprintf("ProjectedAbsentActionOptions key %y must exist in snapshots", k));
        }
        foreach string k in (keys ExclusiveWithOneWayExceptions) {
            list<string> p = k.split(":")[0].split("/");
            assertEq(3, p.size(), sprintf("ExclusiveWithOneWayExceptions key format: %y", k));
            assertTrue(exists snapshots{p[0]}{p[1]}.actions{p[2]},
                sprintf("ExclusiveWithOneWayExceptions key %y must exist in snapshots", k));
        }
    }

    walkCountBoundsTest() {
        # Preload shared REST client dependency so each check measures only the provider module's own load walks
        load_module("RestClientDataProvider");

        # Eager provider modules (before qore#8974: Katana ~440, Instantly ~420, Lemlist ~120 marginal load walks;
        # after batching: <= 15 walks per module: scheme + factory + registerApp + registerActions + generic api-call)
        foreach hash<auto> spec in ((
            {"module": "KatanaDataProvider", "app": "Katana", "min_actions": 100, "max_walks": 15},
            {"module": "InstantlyDataProvider", "app": "Instantly", "min_actions": 100, "max_walks": 15},
            {"module": "LemlistDataProvider", "app": "Lemlist", "min_actions": 25, "max_walks": 15},
        )) {
%ifdef QoreDebug
            dbg_publication_walk_count(True);
%endif
            load_module(spec.module);
%ifdef QoreDebug
            int walks = dbg_publication_walk_count(False);
            assertTrue(walks > 0 && walks <= spec.max_walks,
                sprintf("%s: expected 1..%d load publication walks, got %d", spec.module, spec.max_walks, walks));
%endif
            *list<hash<DataProviderActionInfo>> acts = DataProviderActionCatalog::getActions(spec.app, False);
            assertTrue(acts.size() >= spec.min_actions,
                sprintf("%s registered at least %d actions (got %d)", spec.app, spec.min_actions, acts.size()));
        }

        # Lazy provider modules (before qore#8974: WooCommerce 257 walks, EasyPost 230 walks on getActions(); now <= 8)
        foreach hash<auto> spec in ((
            {"module": "WooCommerceDataProvider", "app": "WooCommerce", "min_actions": 80, "max_walks": 8},
            {"module": "EasyPostDataProvider", "app": "EasyPost", "min_actions": 70, "max_walks": 8},
        )) {
            load_module(spec.module);
            assertTrue(DataProviderActionCatalog::hasLazyAppActions(spec.app),
                sprintf("%s actions remain lazily deferred until first lookup", spec.app));
%ifdef QoreDebug
            dbg_publication_walk_count(True);
%endif
            *list<hash<DataProviderActionInfo>> acts = DataProviderActionCatalog::getActions(spec.app, False);
%ifdef QoreDebug
            int walks = dbg_publication_walk_count(False);
            assertTrue(walks > 0 && walks <= spec.max_walks,
                sprintf("%s: expected 1..%d getActions() publication walks, got %d", spec.app, spec.max_walks, walks));
%endif
            assertTrue(acts.size() >= spec.min_actions,
                sprintf("%s registered at least %d actions (got %d)", spec.app, spec.min_actions, acts.size()));
        }
    }

    #! Normalizes any Qore value into a deterministic JSON-serializable structure
    /** AbstractDataProviderType objects are normalized by class and name, other objects by class,
        call references and closures as "<code>", binary values by SHA-256 and byte length, absolute
        dates by wall-clock ISO-8601 components (without host-local timezone offset so naive date
        literals hash identically across TZ=UTC and local timezones), relative dates by date_info()
        components, and arbitrary-precision numbers as tagged strings. Hash keys are sorted and
        NOTHING-valued entries are omitted so every populated attribute (including False, 0, and "")
        round-trips identically through JSON.
    */
    private static auto normalizeValue(auto v) {
        if (!exists v) {
            return NOTHING;
        }
        int tc = v.typeCode();
        if (tc == NT_OBJECT) {
            if (v instanceof AbstractDataProviderType) {
                return {
                    "__type__": v.className(),
                    "name": v.getName(),
                };
            }
            return {"__object__": v.className()};
        }
        if (tc == NT_CALLREF || tc == NT_CLOSURE) {
            return "<code>";
        }
        if (tc == NT_BINARY) {
            return {
                "__binary__": SHA256(v),
                "size": v.size(),
            };
        }
        if (tc == NT_DATE) {
            if (v.relative()) {
                hash<auto> di = date_info(v);
                return {
                    "__relative_date__": {
                        "year": di.year,
                        "month": di.month,
                        "day": di.day,
                        "hour": di.hour,
                        "minute": di.minute,
                        "second": di.second,
                        "microsecond": di.microsecond,
                    },
                };
            }
            return {"__date__": v.format("YYYY-MM-DDTHH:mm:SS.xx")};
        }
        if (tc == NT_NUMBER) {
            return {"__number__": string(v)};
        }
        if (tc == NT_HASH) {
            hash<auto> out = {};
            foreach string k in (sort(keys v)) {
                auto nv = normalizeValue(v{k});
                if (exists nv) {
                    out{k} = nv;
                }
            }
            return out;
        }
        if (tc == NT_LIST) {
            list<auto> out = ();
            foreach auto elem in (v) {
                push out, normalizeValue(elem);
            }
            return out;
        }
        return v;
    }

    #! Captures registration order and full normalized DataProviderActionInfo digests + key fields for an app
    /** Every action stores readable key fields, per-option "<type>:<sha256[:16]>" digests over the complete
        normalized ActionOptionInfo hash (capturing required, preselected, default_value, allowed_values, ref_data,
        loc, sensitive, has_dependents, on_change, depends_on, desc, etc.), and a full 256-bit SHA-256 digest over
        the complete normalized DataProviderActionInfo record (capturing display_name, short_desc, desc, groups,
        mutates_state, read_only_options, billing, data_provider_info, path, path_vars, output_type, and all options).
    */
    private static hash<auto> captureAppActions(string mod, string app_name) {
        # check_index = False: parityTest() explicitly loads each module, so we must not pull in unrelated
        # provider-index modules (e.g. FilePoller, FtpPoller, Qorus*Services) during catalog lookup
        *list<hash<DataProviderActionInfo>> actual_list = DataProviderActionCatalog::getActions(app_name, False);
        # Evaluate sibling exclusions AFTER getActions() in case the module's own init or lazy callback loaded
        # an optional sibling module (e.g. SalesforceRestDataProvider -> SalesforcePubSubDataProvider)
        hash<string, bool> exclude_actions = {};
        if (mod == "SalesforceRestDataProvider" && get_module_hash().SalesforcePubSubDataProvider) {
            exclude_actions += {
                "enable-change-data-capture": True,
                "new-contact": True,
                "new-lead": True,
                "new-record": True,
                "pubsub-event": True,
                "updated-record": True,
            };
        }
        if (mod == "FileDataProvider" && get_module_hash().FilePoller) {
            exclude_actions."file-received" = True;
        }
        if (mod == "FtpClientDataProvider" && get_module_hash().FtpPoller) {
            exclude_actions."ftp-file-event" = True;
        }
        list<auto> order = ();
        hash<auto> actual_actions = {};
        foreach hash<DataProviderActionInfo> a in (actual_list) {
            # Exclude framework-injected generic API call action and optional external sibling actions
            if (a.action == "make-api-call" || exclude_actions{a.action}
                || (OwnActions{mod} && !inlist(a.action, OwnActions{mod}))) {
                continue;
            }
            push order, a.action;
            hash<auto> norm_action = normalizeValue(a);
            hash<auto> opts = {};
            foreach string ok in (sort(keys a.options)) {
                hash<auto> norm_opt = norm_action.options{ok};
                string type_label = a.options{ok}.type.getName();
                opts{ok} = sprintf("%s:%s", type_label, SHA256(make_json(norm_opt)).substr(0, 16));
            }
            list<auto> groups_list = ();
            foreach string g in (a.groups ?? ()) {
                push groups_list, g;
            }
            list<auto> path_vars_list = ();
            foreach string pv in (a.path_vars ? sort(keys a.path_vars) : ()) {
                push path_vars_list, pv;
            }
            actual_actions{a.action} = {
                "action_code": a.action_code,
                "display_name": a.display_name,
                "groups": groups_list,
                "mutates_state": boolean(a.mutates_state),
                "options": opts,
                "output_type": exists a.output_type
                    ? sprintf("%s:%s", a.output_type.className(), a.output_type.getName())
                    : "<none>",
                "path": a.path,
                "path_vars": path_vars_list,
                "sha256": SHA256(make_json(norm_action)),
            };
        }
        return {
            "order": order,
            "actions": actual_actions,
        };
    }

    #! Parses the snapshot-update env flag so "false"/"0"/"" do not accidentally enable update mode
    private static bool isUpdateMode(*string val) {
        return parse_boolean(val ?? "0");
    }

    parityTest() {
        assertFalse(isUpdateMode(NOTHING), "unset update flag is False");
        assertFalse(isUpdateMode(""), "empty update flag is False");
        assertFalse(isUpdateMode("0"), "'0' update flag is False");
        assertFalse(isUpdateMode("false"), "'false' update flag is False");
        assertTrue(isUpdateMode("1"), "'1' update flag is True");
        assertTrue(isUpdateMode("true"), "'true' update flag is True");

        bool update = isUpdateMode(ENV.QORE_UPDATE_ACTION_SNAPSHOTS);
        # the modules of the other parts keep their snapshots
        hash<auto> updated = update ? snapshots : {};
        list<string> mismatches = ();
        list<string> excl_errors = ();
        hash<string, int> absent_hits = {};
        int checked_modules = 0;
        int checked_actions = 0;

        foreach string mod in (getModules(part)) {
            if (mod == "MongoDbDataProvider") {
                # mongodb is an optional binary module (built only when libmongoc is installed)
                try {
                    load_module("mongodb");
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err == "LOAD-MODULE-ERROR") {
                        if (m_options.verbose) {
                            printf("Skipping MongoDbDataProvider parity check: optional mongodb module not installed\n");
                        }
                        if (update) {
                            updated{mod} = snapshots{mod};
                        }
                        continue;
                    }
                    rethrow;
                }
            }
            if (mod != "DataProvider") {
                load_module(mod);
            }
            hash<auto> mod_expected = snapshots{mod};
            foreach string app_name in (sort(keys mod_expected)) {
                hash<auto> exp_app = mod_expected{app_name};
                list<auto> exp_order = exp_app.order ?? ();
                hash<auto> exp_actions = exp_app.actions ?? {};
                bool missing_onnx = False;
                if (mod == "DataProviderML" && exp_actions.hasKey("onnx-model")) {
                    # DataProviderML requires ml privately without reexporting ML::ml_get_capabilities()
                    load_module("ml");
                    if (!call_function("ML::ml_get_capabilities").has_onnx) {
                        missing_onnx = True;
                        remove exp_actions."onnx-model";
                        exp_order = select exp_order, $1 != "onnx-model";
                    }
                }

                hash<auto> actual_app = captureAppActions(mod, app_name);
                checkExclusiveWithInvariants(mod, app_name, \excl_errors, \absent_hits);
                if (update) {
                    if (missing_onnx && mod_expected{app_name}.actions.hasKey("onnx-model")) {
                        # Preserve onnx-model from existing snapshot when updating on a build without ONNX
                        push actual_app.order, "onnx-model";
                        actual_app.actions."onnx-model" = mod_expected{app_name}.actions."onnx-model";
                    }
                    updated{mod}{app_name} = actual_app;
                    continue;
                }

                ++checked_modules;
                if (exp_order != actual_app.order) {
                    push mismatches, sprintf("%s/%s: exact action registration order mismatch (expected %y, actual %y)",
                        mod, app_name, exp_order, actual_app.order);
                }
                list<string> exp_names = sort(keys exp_actions);
                list<string> actual_names = sort(keys actual_app.actions);
                if (exp_names != actual_names) {
                    push mismatches, sprintf("%s/%s: exact registered action names mismatch (expected %y, actual %y)",
                        mod, app_name, exp_names, actual_names);
                }
                foreach string act_name in (exp_order) {
                    ++checked_actions;
                    if (exp_actions{act_name} != actual_app.actions{act_name}) {
                        push mismatches, sprintf(
                            "%s/%s/%s: exact full normalized DataProviderActionInfo record mismatch",
                            mod, app_name, act_name);
                    }
                }
            }
        }

        assertEq((), excl_errors, sprintf("%d exclusive_with invariant violation(s):\n%s",
            excl_errors.size(), excl_errors.join("\n")));
        list<string> part_modules = getModules(part);
        foreach string k in (keys ProjectedAbsentActionOptions) {
            string kmod = k.split("/")[0];
            if (inlist(kmod, part_modules)) {
                assertEq(1, absent_hits{k} ?? 0,
                    sprintf("ProjectedAbsentActionOptions key %y must be exercised exactly once in part %d", k, part));
            }
        }

        if (!update) {
            assertGt(0, checked_modules, "premise: checked parity for loaded modules");
            assertGt(0, checked_actions, "premise: checked parity for registered actions");
            assertEq((), mismatches, sprintf("%d parity mismatch(es) across %d module/app entries; if they are "
                "intended, run both parts of this test once with QORE_UPDATE_ACTION_SNAPSHOTS=1, which renews "
                "action-batch-snapshots.json, and check the changes in the file:\n%s",
                mismatches.size(), checked_modules, mismatches.join("\n")));
        }

        if (update) {
            list<string> lines = ("{",);
            list<string> mods = sort(keys updated);
            for (int mi = 0; mi < mods.size(); ++mi) {
                string mod = mods[mi];
                lines += sprintf("  %s: {", make_json(mod));
                list<string> apps = sort(keys updated{mod});
                for (int ai = 0; ai < apps.size(); ++ai) {
                    string app = apps[ai];
                    lines += sprintf("    %s: {", make_json(app));
                    lines += sprintf("      \"order\": %s,", make_json(updated{mod}{app}.order));
                    lines += "      \"actions\": {";
                    list<string> acts = sort(keys updated{mod}{app}.actions);
                    for (int ki = 0; ki < acts.size(); ++ki) {
                        string act = acts[ki];
                        string comma = ki < acts.size() - 1 ? "," : "";
                        lines += sprintf("        %s: %s%s", make_json(act),
                            make_json(updated{mod}{app}.actions{act}), comma);
                    }
                    lines += "      }";
                    string acomma = ai < apps.size() - 1 ? "," : "";
                    lines += sprintf("    }%s", acomma);
                }
                string mcomma = mi < mods.size() - 1 ? "," : "";
                lines += sprintf("  }%s", mcomma);
            }
            lines += "}";
            File f();
            f.open2(snap_path, O_CREAT | O_WRONLY | O_TRUNC);
            f.write(lines.join("\n") + "\n");
            f.close();
            hash<auto> reloaded = parse_json(ReadOnlyFile::readTextFile(snap_path));
            assertEq(updated, reloaded, "written action snapshot round-trips identically");
        }
    }

    #! Named one-way exclusive_with exceptions that are intentional
    /** AssemblyAI allows \c language_detection: \c false alongside \c language_code (vendor docs and
        \c RestSchemaActionOperation \c .val() enforcement), so \c language_detection intentionally does not exclude
        \c language_code while \c language_code excludes \c language_detection.
    */
    const ExclusiveWithOneWayExceptions = {
        "AssemblyAiDataProvider/AssemblyAI/create-transcript:language_code->language_detection": True,
        "AssemblyAiDataProvider/AssemblyAI/transcribe:language_code->language_detection": True,
    };

    #! Actions whose required option makes a provider-level alternative unusable and therefore omitted from the action
    const ProjectedAbsentActionOptions = {
        "CsvUtil/Csv/write": ("stream",),
        "FixedLengthUtil/FixedLength/read": ("stream",),
        "FixedLengthUtil/FixedLength/write": ("stream",),
        "SGLangDataProvider/SGLang/generate": ("input_ids",),
    };

    private checkExclusiveWithInvariants(string mod, string app_name, reference<list<string>> errors,
            reference<hash<string, int>> absent_hits) {
        *list<hash<DataProviderActionInfo>> acts = DataProviderActionCatalog::getActions(app_name, False);
        foreach hash<DataProviderActionInfo> act in (acts) {
            if (exists act.get_dynamic_options) {
                act = DataProviderActionCatalog::checkAppActionOptions(app_name, act.action);
            }
            string act_key = sprintf("%s/%s/%s", mod, app_name, act.action);
            if (*list<string> forbidden = ProjectedAbsentActionOptions{act_key}) {
                ++absent_hits{act_key};
                foreach string opt_name in (forbidden) {
                    if (act.options.hasKey(opt_name)) {
                        push errors, sprintf("%s: incompatible option %y must not be offered on this action",
                            act_key, opt_name);
                    }
                }
            }
            if (!act.options) {
                continue;
            }
            foreach hash<auto> opt in (act.options.pairIterator()) {
                if (!opt.value.exclusive_with) {
                    continue;
                }
                if (opt.value.required) {
                    push errors, sprintf("%s: required option %y has exclusive_with %y",
                        act_key, opt.key, opt.value.exclusive_with);
                    continue;
                }
                foreach string peer in (opt.value.exclusive_with) {
                    if (peer == opt.key) {
                        push errors, sprintf("%s: option %y lists itself in exclusive_with",
                            act_key, opt.key);
                    } else if (!act.options.hasKey(peer)) {
                        push errors, sprintf("%s: option %y exclusive_with references absent option %y",
                            act_key, opt.key, peer);
                    } else if (act.options{peer}.required) {
                        push errors, sprintf("%s: option %y exclusive_with references required option %y",
                            act_key, opt.key, peer);
                    } else if (!inlist(opt.key, act.options{peer}.exclusive_with)
                            && !ExclusiveWithOneWayExceptions{sprintf("%s:%s->%s", act_key, opt.key, peer)}) {
                        push errors, sprintf("%s: option %y exclusive_with %y is not reciprocal (%y has %y)",
                            act_key, opt.key, peer, peer, act.options{peer}.exclusive_with);
                    }
                }
            }
        }
    }

    augmentedOptionsTest() {
        # Verify nested { hash<string, hash<ActionOptionInfo>> opts = ...; } augmentations survived batching
        load_module("EasyPostDataProvider");
        load_module("BaseLinkerDataProvider");

        *hash<DataProviderActionInfo> ep_pickup = DataProviderActionCatalog::getAppAction("EasyPost", "buy-pickup");
        assertTrue(exists ep_pickup, "EasyPost/buy-pickup registered");
        assertTrue(ep_pickup.options.pickup_id.has_dependents, "EasyPost/buy-pickup pickup_id.has_dependents");
        assertEq(("refetch",), ep_pickup.options.pickup_id.on_change, "EasyPost/buy-pickup pickup_id.on_change");

        *hash<DataProviderActionInfo> ep_order = DataProviderActionCatalog::getAppAction("EasyPost", "buy-order");
        assertTrue(exists ep_order, "EasyPost/buy-order registered");
        assertTrue(ep_order.options.order_id.has_dependents, "EasyPost/buy-order order_id.has_dependents");
        assertEq(("refetch",), ep_order.options.order_id.on_change, "EasyPost/buy-order order_id.on_change");

        *hash<DataProviderActionInfo> bl_inv =
            DataProviderActionCatalog::getAppAction("BaseLinker", "add-inventory-product");
        assertTrue(exists bl_inv, "BaseLinker/add-inventory-product registered");
        assertTrue(bl_inv.options.inventory_id.has_dependents,
            "BaseLinker/add-inventory-product inventory_id.has_dependents");
        assertEq(("refetch",), bl_inv.options.inventory_id.on_change,
            "BaseLinker/add-inventory-product inventory_id.on_change");

        *hash<DataProviderActionInfo> bl_ord =
            DataProviderActionCatalog::getAppAction("BaseLinker", "set-order-product-fields");
        assertTrue(exists bl_ord, "BaseLinker/set-order-product-fields registered");
        assertTrue(bl_ord.options.order_id.has_dependents,
            "BaseLinker/set-order-product-fields order_id.has_dependents");
        assertEq(("refetch",), bl_ord.options.order_id.on_change,
            "BaseLinker/set-order-product-fields order_id.on_change");
    }

    private static registerTestApp(string name) {
        DataProviderActionCatalog::registerApp(<DataProviderAppInfo>{
            "name": name,
            "display_name": name,
            "short_desc": name,
            "desc": name,
            "groups": (AppGroup::DataTransformation,),
            "logo": "data",
            "logo_file_name": "test.svg",
            "logo_mime_type": MimeTypeSvg,
            "dynamic": True,
        });
    }

    private static hash<DataProviderActionInfo> makeTestAction(string app, string act_name, string desc) {
        return <DataProviderActionInfo>{
            "app": app,
            "action": act_name,
            "path": "/" + act_name,
            "display_name": act_name,
            "short_desc": desc,
            "desc": desc,
            "action_code": DPAT_API,
        };
    }

    lazyDuplicateBatchActionTest() {
        # Documented behaviour change from sequential registerAction() to batched registerActions() inside a lazy
        # callback: sequential registerAction() replaced a same-name action during lazy init, whereas batched
        # registerActions() throws ACTION-ERROR (naming the app and action; recorded as an initialization failure by
        # getActions()) and registers nothing (all-or-nothing).
        string seq_app = "Q8974LazyDupSeqTestApp";
        string batch_app = "Q8974LazyDupBatchTestApp";
        string eager_app = "Q8974EagerDupBatchTestApp";

        # 1. Sequential control: duplicate action inside registerLazyAppActions() replaces the earlier entry
        registerTestApp(seq_app);
        DataProviderActionCatalog::registerLazyAppActions(seq_app, sub () {
            DataProviderActionCatalog::registerAction(makeTestAction(seq_app, "unique-before", "first"));
            DataProviderActionCatalog::registerAction(makeTestAction(seq_app, "dup-action", "first-def"));
            DataProviderActionCatalog::registerAction(makeTestAction(seq_app, "dup-action", "second-def"));
        });
        assertTrue(DataProviderActionCatalog::hasLazyAppActions(seq_app),
            "sequential control app has lazy actions registered before lookup");
        *list<hash<DataProviderActionInfo>> seq_acts = DataProviderActionCatalog::getActions(seq_app, False);
        assertEq(2, seq_acts.size(), "sequential lazy duplicate replaces instead of adding a duplicate");
        *hash<DataProviderActionInfo> seq_dup = DataProviderActionCatalog::getAppAction(seq_app, "dup-action");
        assertTrue(exists seq_dup, "sequential lazy duplicate action is registered");
        assertEq("second-def", seq_dup.short_desc, "sequential lazy duplicate keeps the replacing definition");

        # 2. Batched lazy behaviour: duplicate action inside registerActions() throws ACTION-ERROR (captured by lazy
        #    init into getInitializationFailures()) and commits nothing (all-or-nothing)
        registerTestApp(batch_app);
        DataProviderActionCatalog::registerLazyAppActions(batch_app, sub () {
            DataProviderActionCatalog::registerActions((
                makeTestAction(batch_app, "unique-before", "first"),
                makeTestAction(batch_app, "dup-action", "first-def"),
                makeTestAction(batch_app, "dup-action", "second-def"),
            ));
        });
        assertTrue(DataProviderActionCatalog::hasLazyAppActions(batch_app),
            "batched test app has lazy actions registered before lookup");
        assertEq((), DataProviderActionCatalog::getActions(batch_app, False) ?? (),
            "batched lazy duplicate getActions() returns empty list");
        assertEq((), DataProviderActionCatalog::getActionsNoInit(batch_app) ?? (),
            "all-or-nothing: neither earlier unique action nor duplicate was committed");
        list<hash<DataProviderInitializationFailureInfo>> failures =
            DataProviderActionCatalog::getInitializationFailures((batch_app,));
        assertEq(1, failures.size(), "batched lazy duplicate records one initialization failure");
        assertEq("ACTION-ERROR", failures[0].error, "batched lazy duplicate records exact ACTION-ERROR");
        assertRegex("duplicated", failures[0].description, "failure description reports duplicated action");
        assertRegex(batch_app, failures[0].description, "failure description names the application");
        assertRegex("dup-action", failures[0].description, "failure description names the duplicate action");

        # 3. Direct eager batch call throws exact ACTION-ERROR directly and commits nothing
        registerTestApp(eager_app);
        *hash<ExceptionInfo> caught;
        try {
            DataProviderActionCatalog::registerActions((
                makeTestAction(eager_app, "unique-before", "first"),
                makeTestAction(eager_app, "dup-action", "first-def"),
                makeTestAction(eager_app, "dup-action", "second-def"),
            ));
        } catch (hash<ExceptionInfo> ex) {
            caught = ex;
        }
        assertTrue(exists caught, "eager batched duplicate throws an exception");
        assertEq("ACTION-ERROR", caught.err, "eager batched duplicate throws exact ACTION-ERROR");
        assertRegex("duplicated", caught.desc, "eager error description reports duplicated action");
        assertRegex(eager_app, caught.desc, "eager error description names the application");
        assertRegex("dup-action", caught.desc, "eager error description names the duplicate action");
        assertEq((), DataProviderActionCatalog::getActionsNoInit(eager_app) ?? (),
            "eager all-or-nothing: neither earlier unique action nor duplicate was committed");
    }
}
