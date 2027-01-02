# Implement and test a change to Qore

Start with [how to contribute](CONTRIBUTING.md) for design discussions, build steps and how to send a change.
The [design index](design/README.md) explains the constraints behind the code. Check the
[manual](https://docs.qore.org/) and tests for the behavior a caller can rely on.

## Choose a module boundary

Follow [one worked example](examples/modules/README.md) from a clock string to the length of a visit.
The calculation is small enough to implement entirely in Qore. The native step shows where you could
substitute a library that already does the work.

- **Qore module.** Start with [ClockMinutes.qm](examples/modules/user/ClockMinutes.qm).
  Match the module name and filename, provide version, description, author and license, and put the
  exported functions in a public namespace. Keep parsing and validation in one place. As the module grows,
  use a directory with a module definition and separate class files as in [QoreRepl](qlib/QoreRepl/).
  Follow [module structure](design/qore-module-structure.md) for dependencies, packaging and documentation.
- **Binary module.** Start with [the CMake project](examples/modules/native/CMakeLists.txt).
  Declare the typed interface and document errors in [QPP](examples/modules/native/overlap.qpp).
  Generate the wrapper with the SDK's qpp. In [the descriptor](examples/modules/native/module.cpp),
  register the functions during initialization and install the namespace for each program.
  Take the module API numbers from the headers and the module version from the project.
  See [QPP development](design/qpp-development.md) and [module API compatibility](design/module-api-version.md).
- **Mixed implementation.** [OfficeOverlap](examples/modules/mixed/OfficeOverlap.qm) declares a minimum
  version for each dependency. It owns the office schedule and delegates parsing and arithmetic.
  Test the public function as a caller would, including errors raised by each dependency.
  A user installing this module also needs a compatible native binary for their platform.

### When the module connects to a service

[Choose a provider implementation](design/data-provider-rest-schema-apps.md#choosing-a-path) before
writing a client. For one operation, specify the input and result types, required credentials and
errors. Test discovery and invocation separately. Exercise missing fields, a rejected request and,
for paginated results, the last page. Use local fixtures for repeatable tests. Document the setup
for live integration tests and keep credentials out of source, fixtures and logs.
Follow the [provider guide](design/data-provider-development-guide.md) and
[checklist](design/data-provider-checklist.md) for the applicable steps.

## Code for the next maintainer

- Use four spaces, explicit types and braces around control flow. Follow names and layout in the
  surrounding code. Document units, boundaries, return values and exceptions at the public declaration.
- In C++, put opening braces on the same line. State who owns each resource. Use scope-bound cleanup
  and stop on an exception in the exception sink. The return after raising an error in the example
  exits the wrapper. The caller observes the exception. For objects holding Qore values, check the
  [collector rules for C++ module authors](design/dgc.md#rules-for-c-module-authors).
- For file, process or network access, follow the [sandbox audit](design/module-sandboxing-audit-guide.md).
  Test allowed and denied operations. For blocking work, follow the
  [interruptible I/O guide](doxygen/lang/228_interruptible_io_module_guide.dox.tmpl) and test cancellation
  during a wait, including cleanup. Check [call context](design/call-context.md) across thread boundaries.
- For runtime changes, add a small regression under [examples/test/qore](examples/test/qore/).
  If syntax changes, update the [tree-sitter grammar](modules/astparser/grammars/tree-sitter-qore/grammar.js)
  and its generated files. Check [highlighting](design/doc-code-highlighting.md) as well as parsing.

## Show that it works

For a bug, reproduce the failure on the unchanged code first. Use QUnit to check a normal result,
a boundary and a failure, including the exception identifier. Run the smallest relevant suite first.

- For a bundled Qore module, rebuild its compiled copy before testing. For example, run
  `cmake --build build --target Mime-qmod` then `./run_tests.sh -d qlib/Mime`.
- For a bundled binary module, rebuild it and include its own tests explicitly. For example,
  `QORE_TEST_EXTRA_DIRS=modules/ml/test ./run_tests.sh -d qore/misc` also runs the core misc tests.
- For a standalone module, use the [SDK walkthrough](examples/modules/README.md). Check the installed
  artifact in a fresh process so a build directory cannot conceal missing installation steps.

Give each test its own temporary directory, database objects and loopback ports. Bind port zero and
connect to the address actually bound. Stop every child, including on failure. See the
[test runner guide](examples/test/README.md) for selection and the [repository rules](AGENTS.md)
for execution modes, platform markers and parallel testing. Report the commands, platform, results
and any skipped dependencies. The maintainers run the full suite with other changes.

## Document the contract

Update the reference page and examples with the implementation. Use [Qore table syntax](design/doc-tables.md)
in generated documentation. Follow [release notes](design/release-notes.md) for version bumps and
placement. Distinguish changes to released behavior from corrections to unreleased work.
For changes to the language notes, run `python3 -I doxygen/check-release-notes.py` and
`cmake --build build --target docs-lang-final-fast`, then inspect the rendered page.

If you use an assistant with the Qore documentation server, search for the public class or function
and read the matching version's reference. Keep private code and data local. Verify generated
examples with your own build and explain the result in your contribution.

## Check design and packaging impact

Use these questions before submitting a change. A documentation correction can often explain in
one sentence why installed files and dependencies are unchanged.

- [ ] **Which assumption changed?** Search [design](design/README.md) for the affected subsystem,
  API and failure mode. Update the rationale, constraints, implementation status and paths to tests
  with the code. Check incoming links before renaming or splitting a record. If the rule is also
  taught in a tutorial or searchable contributor guide, check that summary against the source.
- [ ] **Can readers find the decision?** Add or move its entry in the index. Run
  `python3 examples/test/cmake/test_design_index.py`. The check finds missing, duplicate and stale
  entries. Reviewers still need to compare the text with the code and tests.
- [ ] **What changes after installation?** Compare a staged install with the previous file list.
  Check added, moved and removed files, owning packages, build and runtime dependencies, optional
  features, architecture restrictions, license files and upgrade paths. Include tools, headers,
  CMake files, compiled modules, sources, API metadata and documentation.
- [ ] **Will existing binaries load?** Check the [module ABI rule](design/module-api-version.md),
  shared library SONAME and dependent modules. For an incompatible module API change, update the API
  and package metadata together, identify rebuilds and document the upgrade. Run
  `python3 examples/test/cmake/test_module_api_version.py` to compare header and deb/rpm metadata.
- [ ] **Which recipes need the change?** Check each applicable family below, including external
  module repositories. Link companion changes. Record the platform, architecture, checks and
  results. If a target is unavailable, name the outstanding check for its maintainer.
- [ ] **Does the installed package work?** On affected targets test a clean install and upgrade
  in an isolated environment. Start outside the checkout with no build paths, import the affected
  module and exercise a real operation. For SDK changes build and load the
  [external example](examples/modules/README.md) against the installed SDK. Check removal for
  stale modules and files shared with other packages.

### Recipe locations and checks

Use the target's own tools. Metadata checks alone cannot confirm a working installation.

- **deb** — Check [debian/](debian/), including control, rules, install lists and backports,
  and each affected module's Debian files. Build with `dpkg-buildpackage`, run `lintian` and
  the [installed tests](debian/tests/control). See [qualification](debian/README.qualification).
- **rpm** — Check [qore.spec-multi](qore.spec-multi), [RPM helpers](rpm/README.rst) and module
  specs. Build with `rpmbuild`, run `rpmlint` and inspect generated requirements and provides
  with `rpm -qp --requires` and `rpm -qp --provides` on each affected RPM.
- **apk** — Check the target release's `alpine-qore/<release>/<package>/APKBUILD`.
  Review `makedepends` and `depends`, run `apkbuild-lint` and build with `abuild -r`.
- **MacPorts** — Check the port's `Portfile` under `macports-qore`, including variants and
  dependencies. Run `port lint <port>`, install the port and run its test phase where available.
- **Homebrew** — Check `homebrew-qore/Formula/<formula>.rb`. Run `brew audit --strict <formula>`,
  `brew install --build-from-source <formula>` and `brew test <formula>`.
- **FreeBSD pkg (planned)** — Track [the port](https://github.com/qoretechnologies/qore/issues/10498).
  Once available, check the port's dependencies, options and packing list with `portlint -A`
  and a clean `poudriere testport` build before testing installation with `pkg`.
