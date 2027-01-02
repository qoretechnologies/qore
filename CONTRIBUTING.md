# Taking part in Qore

Use Qore and tell us how it goes: ask questions, report what doesn't work, and show what you built. Useful contributions
are welcome too.

## Where to go

| You want to | Go to |
| --- | --- |
| Ask a question | [Discussions: Q&A](https://github.com/qoretechnologies/qore/discussions/categories/q-a) |
| Suggest an idea | [Discussions: Ideas](https://github.com/qoretechnologies/qore/discussions/categories/ideas) |
| Show something you made | [Discussions: Show and tell](https://github.com/qoretechnologies/qore/discussions/categories/show-and-tell) |
| Report a bug | [Issues](https://github.com/qoretechnologies/qore/issues/new/choose) |
| Report a security problem | Privately: see [SECURITY.md](SECURITY.md) |

Bugs in modules with their own repository (such as `module-xml`) are reported here too. Start the title with the module's
name: `module-xml: ...`.

## Contribute

Qore is about getting real work done with technology. That is a broad field, and there is room for ideas from many sides.
Partners, users, and anyone else with something substantial to add are welcome.

### The bar is higher now

We are in the age of agentic AI development. Writing code has become quick and cheap, for us too, so code alone is no
longer much of a contribution. What counts is what an agent does not bring by itself: knowing a real problem, having a
good idea for it, and making sure that the result works.

Use any tools you like, including AI agents. You are responsible for the result: you understand it, you have tested it,
and you can answer questions about it yourself.

### Start with the roadmap

Look at [what is planned for the next version](https://github.com/qoretechnologies/qore/milestone/116). If you have
something to add to it, [raise it in a discussion](https://github.com/qoretechnologies/qore/discussions/categories/ideas):
what do you want to get done, and what is missing in Qore for it? Such discussions are welcome, also if you don't plan to
write any code.

For anything larger than a small fix, please agree on the design with us there before you start.

### What makes a contribution useful

Good examples:
- a module or data provider that connects Qore with a product or service, also your own
- a feature that people need for their work
- a fix for a problem that you ran into
- documentation or an example that explains something that was hard to find out

A pull request says what problem it solves and for whom, and it has tests that you have run.

Every change takes time to review and to maintain. We may therefore close a pull request without a detailed review if it
has no clear use: for example, changes that only tidy up code or comments, or fixes for problems that nobody has.

## Build Qore

To test the current development version, build the `develop` branch.
You need it to test a change: an installed release is too old for the modules of this branch.
On Ubuntu 26.04:

```sh
sudo apt-get install build-essential cmake ninja-build git pkgconf flex bison python3 llvm-dev \
    libssl-dev libpcre2-dev libmpfr-dev libgmp-dev zlib1g-dev libbz2-dev libbrotli-dev libzstd-dev liblz4-dev \
    libkrb5-dev libicu-dev libeigen3-dev libyaml-dev libprotobuf-dev libprotoc-dev protobuf-compiler libutf8proc-dev \
    liburing-dev

git clone https://github.com/qoretechnologies/qore.git
cd qore
cmake -G Ninja -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr/local
cmake --build build
```

[BUILDING](BUILDING) lists the requirements for other systems and the build options.

## Make the change

See the [implementation and testing guide](DEVELOPING.md) for worked module examples, coding conventions,
test selection and documentation checks.

1. Create a branch from `develop` in your fork.
2. For a bug, write a test that fails first, then fix the bug.
3. If you changed a module in `qlib/`, build it again, or the tests use the old version:
   `cmake --build build --target <Module>-qmod`
4. Run the tests for the part that you changed. For example, for the `Mime` module: `./run_tests.sh -d qlib/Mime`
5. Update the documentation if the behavior changed.
6. Check [design and packaging impact](DEVELOPING.md#check-design-and-packaging-impact) and report any untested targets.

Indent with 4 spaces, always use braces with `if`, `for`, `while` and similar statements, declare types, and follow the
style of the file that you are changing.

We run the full tests together with other changes. Your commits then reach `develop` with your name on them, and we tell
you where they landed.

## License of your contribution

Contributions to this repository are accepted under the same terms as the files they change. For the Qore library, that is
the choice of MIT, LGPL and GPL that [README-LICENSE](README-LICENSE) describes. Please send only work that you have the
right to contribute.

## Conduct

Everyone who takes part follows the [code of conduct](CODE_OF_CONDUCT.md).
