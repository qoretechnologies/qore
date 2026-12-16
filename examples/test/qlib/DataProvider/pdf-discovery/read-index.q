# Copyright 2026 Qore Technologies, s.r.o. MIT License
%modern

# the child loads the modules of this tree, not those of the environment
%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%requires ProviderIndexUtil
%requires json

ProviderIndexUtil::setEnvironmentVariable(ARGV[0]);
if (!ProviderIndexUtil::tryGetAppInfo("Qore")) {
    throw "TEST-ERROR", "the regenerated index is missing the Qore app";
}
hash<auto> actions = {};
foreach string name in (("list-form-fields", "get-form-data", "fill-form", "render-page", "extract-text")) {
    if (*hash<auto> action = ProviderIndexUtil::tryGetActionMetadata("PDF", name)) {
        actions{name} = action{"app", "action", "cls", "cls_mod", "path", "desc"};
    }
}
if (ENV.QORE_TEST_EXEC_MODE_FILE.val()) {
    File f();
    f.open2(ENV.QORE_TEST_EXEC_MODE_FILE, O_CREAT | O_TRUNC | O_WRONLY, 0644);
    f.write(string(int((new Program(get_parse_options())).getExecMode())));
    f.close();
}
printf("%s", make_json(actions));
