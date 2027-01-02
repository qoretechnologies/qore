# Qore

![Qore logo](https://github.com/qoretechnologies/qore/raw/develop/doxygen/qore-logo-55x200.png)

Qore is an open-source programming language for integration and automation. It connects databases, network services,
files and AI models, and runs the work in real threads.

```qore
# call a function for each element of a list, in worker threads
list<auto> squares = parallel_map(int sub (int n) { return n * n; }, (1, 2, 3, 4));
printf("%y\n", squares);

# two threads that take the same locks in opposite orders would deadlock: Qore raises an exception instead
Mutex a();
Mutex b();
Counter ready(2);
Queue results();
code worker = sub (Mutex first, Mutex second) {
    first.lock();
    on_exit first.unlock();
    ready.dec();
    ready.waitForZero();
    try {
        second.lock();
        on_exit second.unlock();
    } catch (hash<ExceptionInfo> ex) {
        results.push(ex.err);
    }
};
background worker(a, b);
background worker(b, a);
printf("%s\n", results.get());
```

```
[1, 4, 9, 16]
THREAD-DEADLOCK
```

- **Types and threads:** strict types with inference, no global interpreter lock, and deadlock detection
- **Automatic memory management with destructors:** resources are released at once, also when objects refer to each other
- **Databases:** one API for Oracle, PostgreSQL, MySQL, SQL Server, SQLite and others, with pooling and schema management
- **Protocols:** HTTP/1.1, HTTP/2 and HTTP/3 clients and servers, WebSockets, gRPC, REST, SOAP and more
- **Sandboxing:** run code that you don't trust with limits on what it can reach and use
- **Other languages in the same process:** Java, Python, and JavaScript or TypeScript
- **Compilation:** just in time, or ahead of time to a native program

## Start

- [Website](https://qore.org/)
- [Run Qore on Windows with WSL 2](README-WINDOWS)
- [Language reference](https://docs.qore.org/current/lang/html/index.html) and
  [documentation of all modules](https://docs.qore.org/)
- [Releases](https://github.com/qoretechnologies/qore/releases) and
  [release notes](https://docs.qore.org/current/lang/html/release_notes.html)
- [Example programs](examples/)
- [Editor support](contrib/editors/README.md)

## Build

[CONTRIBUTING.md](CONTRIBUTING.md#build-qore) has the commands for Ubuntu, and [BUILDING](BUILDING) has the requirements,
the options and other systems. [examples/test/README.md](examples/test/README.md) describes the test runner.

## Ask and take part

- [Ask a question](https://github.com/qoretechnologies/qore/discussions/categories/q-a)
- [Report a bug or request a feature](https://github.com/qoretechnologies/qore/issues/new/choose)
- [Show what you made](https://github.com/qoretechnologies/qore/discussions/categories/show-and-tell)
- [Add to the roadmap](https://github.com/qoretechnologies/qore/discussions/categories/ideas): tell us what you want to get done
- [Contribute](CONTRIBUTING.md)
- [Report a security problem privately](SECURITY.md)

## License

You can use the Qore library under the MIT, LGPL or GPL license. [README-LICENSE](README-LICENSE) explains the choice and
lists the licenses of the parts from other projects.
