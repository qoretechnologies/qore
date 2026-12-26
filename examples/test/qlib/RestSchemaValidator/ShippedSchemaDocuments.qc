# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of ShippedSchemaDocuments-1.qtest and -2.qtest: each runs one part (see addPartCase()), so that no test
# takes long

#! Loads every Swagger, OpenAPI and AsyncAPI document in the module directories of qlib with the loader of its format
class ShippedSchemaDocumentsBase inherits QUnit::Test {
    private {
        #! The parse flags of the documents that have errors which must be accepted
        const Flags = {
            # as OpenAiRestClient loads it: it has query parameters of type "object"
            "OpenAiDataProvider/openai-swagger-2.0.yaml": LM_ACCEPT_QUERY_OBJECTS,
            # it has paths that differ only by the names of their parameters; no module loads it
            "AzureDocumentIntelligenceDataProvider/azure-document-intelligence-swagger.json": LM_IGNORE_INVALID_PATHS,
        };

        #! The documents that cannot be loaded, with the error; no module loads them
        /** A document that can be loaded after a change of the loader or of the document is removed from here
        */
        const NotLoaded = {
            # refused: the reference "#/$defs/SpeechStreamEventTypes", which the document does not define at that place;
            # it is the source of the import that makes mistral-openapi.json, which MistralDataProvider loads
            "MistralDataProvider/mistral-openapi-source.yaml": "INVALID-REFERENCE",
            # refused: the empty "required" list of the schema "RankingOptions", which OpenAPI 3.0 does not allow;
            # OpenAiRestClient loads openai-swagger-2.0.yaml
            "OpenAiDataProvider/openai.yaml": "INVALID-FIELD-FORMAT",
        };

        #! Documents of each format: the search must find them
        const Known = {
            "swagger": "MewsRestDataProvider/mews-swagger-2.0.yaml",
            "openapi": "StripeDataProvider/stripe-openapi3.json",
            "asyncapi": "DpqlWebSocket/DpqlApi.asyncapi.yaml",
        };

        string qlib = realpath(get_script_dir() + "/../../../../qlib");
        #! the part of the cases that this test runs (see addPartCase())
        int part;
    }

    constructor(string name, int part) : Test(name, "1.0", \ARGV) {
        self.part = part;

        # each document belongs to one of the two cases
        addPartCase(1, "the modules before M", \loadTests(), (bool sub (string path) { return path < "M"; },));
        addPartCase(2, "the modules from M", \loadTests(), (bool sub (string path) { return path >= "M"; },));

        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs: each case is in one part, and each part is a test
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! Returns the format of each document of the case by its path below qlib
    /** A document has the version of its format under the name of the format
    */
    private hash<string, string> findDocuments(code in_case) {
        hash<string, string> documents = {};
        foreach string file in (glob(qlib + "/*/*.json") + glob(qlib + "/*/*.yaml")) {
            string path = file.substr(qlib.length() + 1);
            if (!in_case(path)) {
                continue;
            }
            string text = ReadOnlyFile::readTextFile(file);
            auto doc = file =~ /\.json$/ ? parse_json(text) : parse_yaml(text);
            if (doc.typeCode() != NT_HASH) {
                continue;
            }
            foreach string format in (keys Known) {
                if (doc.hasKey(format)) {
                    documents{path} = format;
                }
            }
        }
        return documents;
    }

    loadTests(code in_case) {
        hash<string, string> documents = findDocuments(in_case);
        foreach hash<auto> known in (Known.pairIterator()) {
            if (in_case(known.value)) {
                assertEq(known.key, documents{known.value}, known.value);
            }
        }
        foreach string path in (keys Flags + keys NotLoaded) {
            if (in_case(path)) {
                assertTrue(documents.hasKey(path), path);
            }
        }
        # the errors of all documents are reported together
        hash<string, string> errors = {};
        foreach string path in (sort(keys (documents - keys NotLoaded))) {
            try {
                loadDocument(path, documents{path}, Flags{path});
            } catch (hash<ExceptionInfo> ex) {
                errors{path} = ex.err + ": " + ex.desc;
            }
        }
        assertEq({}, errors, "the documents that do not load");

        # a document or a flag that is no longer an exception is removed from the lists
        foreach hash<auto> i in (NotLoaded.pairIterator()) {
            if (in_case(i.key)) {
                assertThrows(i.value, \loadDocument(), (i.key, documents{i.key}), i.key);
            }
        }
        foreach string path in (keys Flags) {
            if (in_case(path)) {
                assertThrows(Flags{path} == LM_IGNORE_INVALID_PATHS ? "INVALID-PATH-COMPONENT" : "INVALID-FIELD-VALUE",
                    \loadDocument(), (path, documents{path}), path + " without its flag");
            }
        }
    }

    private loadDocument(string path, string format, *int parse_flags) {
        *hash<auto> opts = exists parse_flags ? {"parse_flags": parse_flags} : NOTHING;
        string file = qlib + "/" + path;
        switch (format) {
            case "swagger": SwaggerLoader::fromFile(file, opts); break;
            case "openapi": OpenApi3Loader::fromFile(file, opts); break;
            case "asyncapi": AsyncApi3Loader::fromFile(file); break;
        }
    }
}
