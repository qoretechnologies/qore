"""Check direct qlib provider requirements against the APIs used by each module."""
from pathlib import Path
import re
import tempfile
import unittest


QLIB = Path(__file__).resolve().parents[3] / "qlib"
REQUIREMENT = re.compile(
    r"^%requires(?:\(reexport\))?[ \t]+(DataProvider|ConnectionProvider)\b(?:[ \t]*>=[ \t]*([\d.]+))?", re.M
)
NON_CODE = re.compile(r"""/\*.*?\*/|\#[^\n]*|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'""", re.S)

# In addition to public declarations, track distinctive methods and inherited
# contracts. A bare method name like getName or pollOnce has unrelated owners.
# DpqlActionSession dates its constructor, not the class.
# Watch subclasses depend on the 3.13 checkpoint protocol.
CONTRACTS = {
    "DataProvider": {
        "2.2": "getSchemaObjectImpl",
        "2.5": "getEventTypesImpl getMessageTypesImpl sendMessageImpl",
        "3.0": "addQoreFields getExampleEventDataImpl getRequestTypeWithDataImpl getReferenceDataImpl",
        "3.3": "getRequestTypeWithOptionsImpl getEventTypesWithOptionsImpl validateDpqlExpression "
               "parseDpqlExpression tryGetActionOptionsForRequestWithOptionsImpl",
        "3.4": "DpqlActionSession",
        "3.5": "hasGenericApiCallChildImpl getRestClientForGenericCallImpl processRecordsShapeImpl",
        "3.6": "registerAppFileApi getWatchStreamIdentityImpl",
        "3.8": "registerDiscoveryInventoryProvider getConstraints",
        "3.9": "finishCreateImpl",
        "3.11": "registerLazyValue getLazyValue registerLazyAppActions AbstractDataProvider::getFieldPath "
                "AbstractDataProvider::getFieldListOption DpqlSerializer::fieldReferenceForKey",
        "3.12": "mayRegisterShared EncodingErrorsOptionInfo valueNeedsResolution",
        "3.13": "checkSharedRegistrationOf getShapedValueImpl AbstractWatchDataProviderBase "
                "AbstractOrderedWatchDataProvider AbstractTimestampWatchDataProvider advanceWatchCursor",
        "3.15": "DataProviderWebhook::getMaskedUrl freezeForCaller",
    },
    "ConnectionProvider": {
        "2.0": "getDataProviderImpl getDataProviderSubtypesImpl",
        "2.2": "getAsyncImpl getAsync",
        "3.1": "getFileLocationHandlerImpl supportsFileLocationsImpl getLentTargetSource getLentDataProviderSource "
               "getConnectionDomainsImpl takeLentTargetSnapshot publishStableRegistrySnapshot getRegistryRevision "
               "canUseFilePathsImpl",
        "3.2": "getAsyncTlsManagerOptions",
    },
}


def version(text):
    return tuple(map(int, text.split("."))) if text else ()


def api_versions(provider):
    # Bind @since only to the declaration immediately following its doc block.
    declaration = re.compile(
        rf"@since %?{provider} (\d+\.\d+(?:\.\d+)?)(?:(?!\*/).)*?\*/\s*"
        r"public (?:[\w<>*, ]+ )?(?:class|hashdecl|enum|sub) +(\w+)", re.S
    )
    api = {}
    for path in (QLIB / provider).glob("*.q[mc]"):
        for since, name in declaration.findall(path.read_text()):
            api[name] = version(since)
    for since, names in CONTRACTS[provider].items():
        for name in names.split():
            api[name] = max(api.get(name, ()), version(since))
    return api


def requirements(qlib=QLIB):
    apis = {name: api_versions(name) for name in CONTRACTS}
    for path in sorted(qlib.rglob("*.qm")):
        main = NON_CODE.sub(" ", path.read_text())
        matches = list(REQUIREMENT.finditer(main))
        if not matches:
            continue
        code = main
        if path.parent.name == path.stem:
            code += "\n" + "\n".join(NON_CODE.sub(" ", p.read_text()) for p in path.parent.glob("*.qc"))
        names = set(re.findall(r"\b\w+\b", code))
        names.update(re.findall(r"(?=\b(\w+::\w+)\b)", code))
        for match in matches:
            provider, minimum = match.groups()
            api = apis[provider]
            used = names.intersection(api)
            if used:
                newest = max(used, key=lambda n: (api[n], n))
                if version(minimum) < api[newest]:
                    yield path, match, ".".join(map(str, api[newest])), newest


class ProviderRequirements(unittest.TestCase):
    def test_requirements(self):
        errors = [f"{p.name}: {m[0]} needs >= {v} for {name}" for p, m, v, name in requirements()]
        if errors:
            self.fail("\n" + "\n".join(errors))

    def test_scan(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            module = root / "Example"
            module.mkdir()
            main = module / "Example.qm"
            main.write_text("%requires(reexport) DataProvider >= 3.9\n"
                            "/* %requires ConnectionProvider\nconnection_scheme_presentation() */\n"
                            "# freezeForCaller()\n")
            (module / "Example.qc").write_text('DataProvider::checkSharedRegistrationOf(x); "freezeForCaller";')
            client = root / "Client.qm"
            client.write_text("%requires ConnectionProvider\nConnectionProvider::connection_scheme_presentation();")
            self.assertEqual([(p, v) for p, _, v, _ in requirements(root)], [(client, "3.1"), (main, "3.13")])
            main.write_text("%requires DataProvider >= 3.14\n")
            client.write_text("%requires ConnectionProvider >= 3.1\nconnection_scheme_presentation();")
            self.assertEqual(list(requirements(root)), [])


if __name__ == "__main__":
    unittest.main()
