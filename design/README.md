# Design references

Use this directory to understand **why a constraint exists and which changes must preserve it**.
For a first contribution, read [CONTRIBUTING.md](../CONTRIBUTING.md). For public behavior check the
[language and module manuals](https://docs.qore.org/) and the tests on the branch you are changing.
A proposal, benchmark or migration history alone does not establish current behavior.

## Where to start

- Adding a module? Read [module structure](qore-module-structure.md), including dependencies,
  installation, tests and the final checklist. For a native module also read
  [QPP](qpp-development.md), [binary compatibility](module-api-version.md) and
  [the rules for module authors in the collector design](dgc.md#rules-for-c-module-authors).
- Writing a provider? [Choose an integration path](data-provider-rest-schema-apps.md#choosing-a-path),
  then follow the [development guide](data-provider-development-guide.md) and
  [implementation checklist](data-provider-checklist.md).
- Opening files, connecting to services or starting background work? Check the
  [sandbox audit](module-sandboxing-audit-guide.md), [call context](call-context.md) and
  [interruptible I/O guide](../doxygen/lang/228_interruptible_io_module_guide.dox.tmpl).
- Changing documented behavior? See [release notes](release-notes.md), [tables](doc-tables.md)
  and [the test runner](../examples/test/README.md).

## Maintaining this directory

Update the design record with the code when its contract changes. State what is implemented,
separate proposals from current behavior and link the code and tests that establish it.
Keep a short record if a decision has its own invariant, failure case or test. Extend an existing
record when the same readers need the same context. Split along distinct tasks or ownership
boundaries and preserve incoming links. Add the document to the relevant section below.
Keep pending ideas in [design-pending](../design-pending/) until a decision is made.
List each Markdown file once under its topic, sorted by path within the topic, using one bullet per file.
Run `python3 examples/test/cmake/test_design_index.py` from the repository root.

## Topics

- [Module authors](#module-authors)
- [Data providers and actions](#data-providers-and-actions)
- [Documentation, builds and maintenance](#documentation-builds-and-maintenance)
- [Language, types and parsing](#language-types-and-parsing)
- [Syntax tools and debugging](#syntax-tools-and-debugging)
- [Compiler and artifacts](#compiler-and-artifacts)
- [Concurrency and lifetimes](#concurrency-and-lifetimes)
- [Sandbox and permissions](#sandbox-and-permissions)
- [Sockets, files and transport](#sockets-files-and-transport)
- [HTTP and REST](#http-and-rest)
- [Modules, schemas and integration](#modules-schemas-and-integration)
- [Databases and queries](#databases-and-queries)
- [Time, text and values](#time-text-and-values)
- [Measurements and performance](#measurements-and-performance)

## Module authors

Start with layout and loading. For native code, check QPP, module API versioning and ownership before exporting types.

- [API Metadata Generation for Qore Modules](api-metadata-for-modules.md)
- [Distributed Garbage Collection (DGC)](dgc.md)
- [Hashdecls in C++ (Design Notes)](hashdecls-cpp.md)
- [Binary module API version](module-api-version.md)
- [The module C++ API mechanism](module-cpp-api.md)
- [Qore Module Structure and Conventions](qore-module-structure.md)
- [QPP Development Guide](qpp-development.md)

## Data providers and actions

Choose a hand-written or schema-driven integration first. Use the checklist for both, then verify registration, types and discovery.

- [Action-Based Session Services](action-session-services.md)
- [Async Completion Actions — Declarative I/O Building Blocks](async-completion-actions.md)
- [Installed i18n Catalog Reconciliation](catalog-install-reconciliation.md)
- [Data Provider Implementation Checklist](data-provider-checklist.md)
- [Data Provider Development Guide](data-provider-development-guide.md)
- [Data Provider Discovery and Publication Qualification](data-provider-discovery-qualification.md)
- [REST-Schema-Driven Application Modules](data-provider-rest-schema-apps.md)
- [DataProvider Semantic String Types](data-provider-semantic-string-types.md)
- [Soft-list missing values](data-provider-soft-list-values.md)
- [FHIR R4 JSON Artifact Generation Gate](fhir-r4-artifact-generation.md)
- [Generic "Make an API call" Action](generic-api-call-action.md)
- [Google provider metadata without live discovery](google-provider-metadata.md)
- [Live-API Tests for AI Provider DataProviders](live-provider-tests.md)
- [Mistral data provider](mistral-data-provider.md)
- [Pipeline Processors — How It Works](pipeline-processors-readme.md)
- [Provider-index action summaries](provider-index-action-summaries.md)
- [Provider-index app and action failures](provider-index-failures.md)
- [Stable provider-index content and module dependencies](provider-index-identity.md)
- [Provider index routing file checksum](provider-index-routing.md)
- [Provider-index type description tables](provider-index-type-tables.md)
- [External References of REST Schemas](rest-schema-external-references.md)

## Documentation, builds and maintenance

Consult the format rules before editing reference pages. Image and dependency records describe particular builds.

- [Atomic Link Outputs](atomic-link-outputs.md)
- [CI: the nightly run of the security tests](ci-nightly-security.md)
- [CI: the service containers come from the qore-test-base registry, by digest](ci-service-images.md)
- [CI: the qore-test-base images of a pipeline are resolved to digests at its start](ci-test-base-image-digests.md)
- [CI: the nightly check of the vendors' API documents](ci-vendor-api-documents.md)
- [Compile Race Guard](compile-race-guard.md)
- [September 2026 source dependency refresh](dependency-refresh-2026-09.md) — historical context
- [October 2026 c-ares refresh](dependency-refresh-2026-10.md) — historical context
- [Qore code highlighting in the doxygen documentation](doc-code-highlighting.md)
- [Documentation Tables](doc-tables.md)
- [Links of Type Names in the Module Documentation](doc-type-links.md)
- [libqore symbol binding (qore#7936)](libqore-symbol-binding.md)
- [The runners of the qmod build cache](qmod-build-cache-runners.md)
- [The qmod Build Cache](qmod-build-cache.md)
- [Language Release Notes](release-notes.md)

## Language, types and parsing

Use these records when changing language semantics, parsing, type checks or reflection. Check proposed changes against the manual and tests.

- [Builtin external member gates](builtin-member-write-gates.md)
- [`char` Value Type](char-type.md)
- [Closure-bound local variables](closure-bound-locals.md)
- [Const Methods Builtin Annotation Audit](const-methods-builtin-audit.md) — historical context
- [Const Methods and Shallow Const Receivers](const-methods.md)
- [Container element folding](container-element-folding.md)
- [Declaration ownership for binary modules](declaration-lifetime-api.md)
- [Freeing retired derived types and the declarations they name](derived-type-retirement.md)
- [Exact scalar conversion and temporary ownership](exact-scalar-conversion.md)
- [Final Methods Across the Class Hierarchy](final-methods.md)
- [Generic Builtin Class Conversion Checklist](generic-builtin-class-conversion-checklist.md)
- [Generic Class Types - Implementation](generic-class-types.md)
- [Generic Phase 4: Static Methods And Hashdecls Checklist](generic-phase4-static-and-hashdecl-checklist.md) — historical context
- [Strings That Are Not Valid in Their Encoding](invalid-encoding-entry-points.md)
- [Lexical compatibility options (#5831)](lexical-compatibility-options.md) — recheck status
- [Locked Parse Options](locked-parse-options.md)
- [Qore Named Arguments — Design](named-arguments.md)
- [Namespace Resolution](namespace-resolution.md)
- [Optional common type folding](optional-common-type-folding.md)
- [Parser lvalue type propagation](parser-lvalue-type-propagation.md)
- [Pending class types](pending-class-type.md)
- [Privileged class members reachable by subclasses](privileged-class-members.md)
- [Calls of Builtin Pseudo-Methods Without Arguments](pseudo-method-no-arg-calls.md)
- [Qore Language Traps](qore-language-traps.md)
- [Readonly `const` Bindings](readonly-const-bindings.md)
- [Reflection Caller-Privilege Model](reflection-caller-privilege.md)
- [Reflection Method Enumeration](reflection-method-enumeration.md)
- [Reflection Type Object Reference Management (Issue #4816)](reflection-type-refs.md)
- [Selector-segment loop of lazily iterated lists of selectors](selector-segment-loop.md)
- [Reads of members of self without a linear search (#6272)](self-member-binding.md)
- [Streaming Operators](streaming-operators.md)

## Syntax tools and debugging

Check grammar, recovery and debugger behavior together when syntax or source locations change.

- [Brace-delimited regular expressions in astparser](astparser-brace-regex.md)
- [Context-dependent keywords in astparser](astparser-keyword-identifiers.md)
- [Parse directives in astparser](astparser-parse-directives.md)
- [Parse errors in astparser](astparser-parse-errors.md)
- [Scoped names in astparser](astparser-scoped-names.md)
- [Walking syntax trees in astparser](astparser-tree-walks.md)
- [Coding-Support Diagnostics — Design](coding-support-diagnostics.md)
- [Debugger flow at a step event: modeled IR edges (issues #6201, #6200 break/continue)](debug-flow-edges.md)
- [Debugger data breakpoints (qore#5565)](debugger-data-breakpoints.md)

## Compiler and artifacts

Read the IR and execution model before changing lowering, ownership, linking, cache identity or generated artifacts.

- [AOT Constant Initialization Recovery](aot-constant-init-recovery.md)
- [AOT Constant Value References](aot-constant-value-references.md)
- [AOT EH Cleanup Dominance](aot-eh-cleanup-dominance.md)
- [AOT feature words (qore#8615)](aot-feature-words.md)
- [AOT automatic function-body outlining](aot-function-outlining.md) — recheck status
- [AOT Modules of a Build Tree and Their Sources](aot-linked-module-sources.md)
- [AOT Module Initialization and Program Lifetime](aot-module-init-program-lifetime.md)
- [AOT Object Files and Module Artifacts](aot-object-files-and-module-artifacts.md)
- [Optional-Module Variants of AOT Modules](aot-optional-module-variants.md)
- [Script-Context AOT](aot-script-context.md)
- [AOT Calls of `<string>::split()` and `trim()`](aot-string-split-trim.md)
- [IR Block-Scope Unwind Cleanup](ir-block-scope-unwind.md)
- [IR Exception-Branch Temp Scope](ir-exception-branch-temp-scope.md)
- [IR Loop-Jump Temp Scope](ir-loop-jump-temp-scope.md)
- [JIT compile cost budget](jit-compile-cost-budget.md)
- [JIT storage for recursive closure-use locals](jit-recursive-closure-locals.md)
- [Lvalue Loads in Qore IR](lvalue-loads-in-ir.md)
- [Parameters that take their arguments over](param-take-over.md)
- [The Incremental qcc Object-Group Scheduler](qcc-incremental-scc-scheduler.md)
- [Qore IR Design](qore-ir-spec.md)
- [Qore JIT and AOT Current Design](qore-jit-aot-current-state.md)
- [Standard entries that call their fast entries (qore#8304)](standard-entry-wrapper.md)

## Concurrency and lifetimes

Consult the owning thread, cancellation and teardown contracts before handing work or references between threads.

- [Background expressions in the compiled tiers](background-helpers.md)
- [Call Contexts (qore#6245)](call-context.md)
- [Call stack publication](call-stack-publication.md)
- [Cooperative Cancellation for Qore](cooperative-cancellation.md)
- [Deferred release of nested code](deferred-release.md)
- [Foreign threads at the end of the process](foreign-threads-at-exit.md)
- [Fork handlers: process-wide locks in a child created with fork()](fork-handlers.md)
- [Inheritance of user-defined gates](gate-inheritance.md)
- [Lent Program Calls](lent-program-calls.md)
- [Modern Threading Primitives for Qore](modern-threading-primitives.md)
- [Module Code at the Program Barrier](module-code-program-barrier.md)
- [on_block_exit handlers in native code](native-block-exit-handlers.md)
- [Program teardown and shared-class lifetime](program-teardown-lifetime.md)
- [Program Thread Entry and Exit Handlers](program-thread-entry-handlers.md)
- [Program Thread Lifecycle Events](program-thread-lifecycle-events.md)
- [Bounds of the loops that release values (qore#9751)](release-loop-bounds.md)
- [Read-write lock: lock-free readers](rwlock-lock-free-readers.md)
- [Indexed container deserialization ownership](serializable-indexed-container-ownership.md)
- [Shared-Object Write Gate for Functional-Domain-Restricted Programs (qore#9015)](shared-object-write-domains.md)
- [Update scopes of shared objects (qore#8245)](shared-update-scopes.md)
- [The lifetime of temporary values](temporary-lifetime.md)
- [Thread Capability Scope](thread-capability-scope.md)
- [Thread-Local Variable Handling (Design Notes)](thread-local-variable-handling.md)

## Sandbox and permissions

Start with the module audit, then follow the specific operation, caller identity, resource or policy boundary.

- [Embedded Logic in Governed Calls](governed-call-embedded-logic.md)
- [Host attestation (qore#8257)](host-attestation.md)
- [Module Restrictions and Module Parse Option Masks](module-parse-option-masks.md)
- [Module Sandboxing Audit and Implementation Guide](module-sandboxing-audit-guide.md)
- [Password hashing and key derivation](password-hashing.md)
- [Pinned Paths](pinned-paths.md)
- [Pooled Connections and the Network Sandbox](pooled-connection-sandbox.md)
- [Changing the rules of a sandbox manager in use](sandbox-live-rule-update.md)
- [Sandbox provenance](sandbox-provenance.md)
- [Published objects (qore#6945, qore#6947)](sandbox-published-objects.md)
- [Sandbox raw datasource policy (qore#8320)](sandbox-raw-datasource-policy.md)
- [Sandbox resource limits](sandbox-resource-limits.md)
- [Trusted-only fast path of the caller classification](sandbox-trusted-fast-path.md)
- [Sealed OAuth2 credentials](sealed-oauth2-credentials.md)
- [SSH Credential & Host-Key Trust Provider](ssh-credential-provider.md)
- [Thread Sandbox Inheritance](thread-sandbox-inheritance.md)
- [Functional-domain declarations on Qore code (qore#5803)](user-functional-domains.md)

## Sockets, files and transport

Use the controller model, readiness and cancellation rules for I/O changes. Check protocol-specific behavior below.

- [Address resolution hints](address-resolution-hints.md)
- [Async I/O controller: a deleted socket object must evict its operation](async-io-deleted-socket.md)
- [Async Socket I/O Design](async-socket-io.md)
- [Named-Connection File Locations (`conn://`)](file-location-connections.md)
- [io_uring Integration for Async File I/O on Linux](linux_io_uring.md)
- [Readiness waits on named pipes](named-pipe-waits.md)
- [Blocking I/O on nonblocking descriptors](nonblocking-descriptor-io.md)
- [QUIC datagrams that a send does not send](quic-send-retry.md)
- [In-memory TLS identities (#9164)](ssl-generation.md)
- [The standard-stream guard of File](standard-stream-guard.md)
- [Synchronous socket calls without a thread hand-off (#5587, step 2)](sync-socket-first-step.md)
- [Duplex TLS polling](tls-duplex-polling.md)
- [TLS transport BIO](tls-transport-bio.md)
- [WebSocket receive limit of a server connection](websocket-receive-limit.md)

## HTTP and REST

For new client work start with the async migration guide. Check the protocol, handler and lifetime records for the affected path.

- [HTTP Streaming Client APIs for MCP](HTTP-stream-client.md)
- [Unified HttpClientIo Module Design](HttpClientIo.md)
- [Per-connect ALPN negotiation in HttpClientConnectionManagerBase](conn-mgr-alpn-negotiation.md)
- [HTTP message body character encoding](http-body-charset.md)
- [Async happy-eyeballs races in HttpClientIo](http-client-async-happy-eyeballs.md)
- [Port HttpClientConnectionManager basics to C++](http-client-manager-cpp-port.md) — recheck status
- [HTTPClient request events over the connection manager](http-client-request-events.md)
- [HTTP Redirects, URI Resolution, and Resource Metadata](http-redirects-and-resource-metadata.md)
- [HTTP request text encoding](http-request-encoding.md)
- [HttpServer `after_send`: running handler code after the response has been sent](http-server-after-send.md)
- [Handler threads of one HTTP/2 or HTTP/3 connection](http-server-connection-handler-threads.md)
- [HttpServer graceful drain on stop (qore#5899)](http-server-drain.md)
- [HTTP server fast routes: answering on the async I/O thread](http-server-fast-routes.md) — proposal
- [HttpServer handler context boundary: server frames and their marker](http-server-handler-context-boundary.md)
- [HttpServer log callback: a value of the application with each message about a request](http-server-log-context.md)
- [HTTP/1.1 buffered request bodies are sent full-duplex](http1-buffered-request-duplex.md)
- [HTTP/1 client connection persistence](http1-client-persistence.md)
- [HTTP/1 persistent session queue ownership](http1-persistent-session-queues.md)
- [HTTP/3 Client Bidirectional Streaming](http3-client-bidi-streaming.md)
- [HTTP/3 Performance: Analysis and Optimization Roadmap](http3-performance.md) — historical context
- [The End of an HTTP/3 Server Stream and the Datagrams of a QUIC Connection](http3-stream-end-and-datagrams.md)
- [Migrating qlib modules to asynchronous HTTP I/O](qlib-async-http-migration.md)
- [REST polling operation lifetime](rest-ping-lifetime.md)
- [REST request targets](rest-request-targets.md)
- [Sync HTTPClient dispatch via async C++ poll ops](sync-httpclient-as-async-wrapper.md) — historical context
- [URI Reference Validation](uri-reference-validation.md)
- [Static-file caching and compression](webutil-static-files.md)

## Modules, schemas and integration

Read the relevant format, protocol or module design before changing an integration. Migration records explain prior layouts.

- [AI Protocol Support](ai-protocol-support.md)
- [Arrow/DataFrame Integration](arrow-dataframe-integration.md)
- [AsyncAPI Schema Generation](asyncapi-schema-generation.md)
- [The builtin `avro` module](avro-module.md)
- [Charts from Qore records](charts.md)
- [Data Schema Format Specification (.ysm / .jsm)](data-schema-format.md)
- [Ready EDI Actions in `EdifactUtil` (`EANCOM-2002-S3-D01B`)](edifact-edi-actions.md)
- [EDIFACT in Qore](edifact-in-qore.md)
- [Fireworks AI integration](fireworks-ai.md)
- [GraphQL Modules — Design](graphql-modules.md)
- [Migrating module-json into Qore](json-module-migration.md) — historical context
- [JSON-LD in Qore](jsonld.md)
- [Kerberos 5 / GSSAPI / SPNEGO Integration](kerberos-integration.md)
- [LLM Chat Streaming](llm-streaming.md)
- [ML Module Architecture](ml-architecture.md)
- [Model Artifact Packages](model-artifact-packages.md)
- [Monitoring expected arrivals](obligations.md)
- [OpenAPI 3 Schema Generation](openapi3-schema-generation.md)
- [Plugin Types and Dense Data](plugin-types-and-dense-data.md)
- [JSON Module Enhancement Design: Streaming and Schema Support](streaming-and-schema-design.md)
- [TOON Support in the json Module](toon-support.md)
- [Bundling YAML with Qore](yaml-module-migration.md) — historical context

## Databases and queries

Check the connection and query semantics before modifying drivers, schema operations or DPQL.

- [Datasource Mutation Observer Design](datasource-mutation-observer.md)
- [Database connections in a child created with fork()](dbi-fork.md)
- [DPQL Integration Guide](dpql-integration.md)
- [DPQL Syntax Reference](dpql-syntax.md)
- [Catalog Reads of a Schema Alignment](sqlutil-align-catalog.md)
- [SqlUtil Partition Architecture](sqlutil-partitions.md)
- [SqlUtil Table Name Resolution](sqlutil-table-resolution.md)

## Time, text and values

Use the relevant parsing, representation and conversion rules when changing built-in values.

- [Checked date parsing with an explicit time zone](checked-timezone-date-parsing.md)
- [Date offsets at the represented instant](date-utc-offset.md)
- [Extended years in native date strings](extended-calendar-years.md)
- [Locale-independent string-to-float parsing](locale-independent-float-parsing.md)
- [Inline Short String Storage](short-string-storage.md)
- [ASCII Prefix Cache of Strings](string-ascii-prefix-cache.md)
- [Exceptions of the String Fast Paths](string-fast-path-exceptions.md)
- [TZif zoneinfo files](tzif-zone-files.md)
- [Unicode Case Mapping](unicode-case-mapping.md)
- [UTF-16 Strings](utf16-strings.md)
- [WorkCalendar 1.0](work-calendar.md)

## Measurements and performance

Read the methodology and workload before comparing costs. Benchmark results are specific to their recorded environments.

- [Cost of synchronous Socket calls and ordinary HttpServer handlers (#5587, remainder of #5579)](benchmarks/5587/README.md) — historical context
- [The cost of creating and destroying objects](object-construction-cost.md)
- qcc benchmark evidence for #5542 — [component](benchmarks/qcc-5542-core-component.txt) and [results](benchmarks/qcc-5542-results.json)
