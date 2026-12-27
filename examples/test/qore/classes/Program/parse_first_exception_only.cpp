/* Copyright (C) 2026 Qore Technologies, s.r.o.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
// QoreProgram::parseFile() with only_first_except: each parse reports its first error, also if an earlier parse of the
// same Program has reported one
#include <qore/Qore.h>

#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>

static unsigned checks = 0;

static void require(bool valid, const std::string& message) {
    ++checks;
    if (!valid) {
        throw std::runtime_error(message);
    }
}

//! returns the number of exceptions in the sink
static unsigned count_exceptions(ExceptionSink& xsink) {
    if (!xsink) {
        return 0;
    }
    ExceptionSink xs;
    ReferenceHolder<QoreHashNode> info(xsink.getExceptionInfo(), &xs);
    unsigned rv = 0;
    for (const QoreHashNode* h = *info; h; ) {
        ++rv;
        QoreValue next = h->getKeyValue("next");
        h = next.getType() == NT_HASH ? next.get<const QoreHashNode>() : nullptr;
    }
    return rv;
}

static std::string write_file(const std::string& dir, const char* name, const char* text) {
    std::string path = dir + "/" + name;
    std::ofstream(path) << text;
    return path;
}

//! parses a file and requires the given number of exceptions
static void parse(QoreProgram& pgm, const std::string& path, unsigned exceptions, const char* what) {
    // names the file that the next "exception(s) skipped" line on stderr belongs to
    std::fprintf(stderr, "file: %s\n", path.substr(path.rfind('/') + 1).c_str());
    ExceptionSink xsink;
    pgm.parseFile(path.c_str(), &xsink, nullptr, 0, true);
    unsigned found = count_exceptions(xsink);
    xsink.clear();
    require(found == exceptions, std::string(what) + ": " + std::to_string(found) + " exceptions");
}

static void run(const std::string& dir) {
    ExceptionSink xsink;
    QoreProgramHelper pgm(PO_NEW_STYLE | PO_ALLOW_REPARSE | PO_NO_THREAD_INFO, xsink);
    require(!xsink, "cannot create the Program");

    const std::string missing = dir + "/missing.q";
    parse(**pgm, missing, 1, "a file that cannot be opened");
    parse(**pgm, missing, 1, "the same file again");

    parse(**pgm, write_file(dir, "two.q", "int sub a1() { return no_such_1(); }\n"
        "int sub a2() { return no_such_2(); }\n"), 1, "a file with two errors");
    require(!pgm->existsFunction("a1") && !pgm->existsFunction("a2"), "the file with two errors is committed");

    parse(**pgm, write_file(dir, "one.q", "int sub b1() { return no_such_3(); }\n"), 1, "a file with an error");
    require(!pgm->existsFunction("b1"), "the file with an error is committed");

    parse(**pgm, write_file(dir, "option.q", "int sub c1() { return gettid(); }\n"), 1,
        "a file with a call that the parse options do not allow");
    require(!pgm->existsFunction("c1"), "the file with the refused call is committed");

    // the evaluation of the constant fails before the function is initialized, whose error is skipped
    parse(**pgm, write_file(dir, "constant.q", "const E0 = 1 / 0;\nint sub e1() { return no_such_4(); }\n"), 1,
        "a file with a constant whose evaluation fails and a parse error");
    const QoreNamespace* ns = nullptr;
    require(!pgm->findNamespaceConstant("E0", ns) && !pgm->existsFunction("e1"),
        "the file with the constant is committed");

    parse(**pgm, write_file(dir, "good.q", "int sub d1() { return 5; }\n"), 0, "a file without errors");
    require(pgm->existsFunction("d1"), "the file without errors is not committed");

    // the caller's sink has an exception already: no second one is added
    pgm->parseFile(missing.c_str(), &xsink, nullptr, 0, true);
    pgm->parseFile(missing.c_str(), &xsink, nullptr, 0, true);
    unsigned found = count_exceptions(xsink);
    xsink.clear();
    require(found == 1, "two files with one sink: " + std::to_string(found) + " exceptions");
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <directory for the files>\n", argv[0]);
        return 2;
    }
    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);
    int status = 0;
    try {
        run(argv[1]);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL after %u checks: %s\n", checks, error.what());
        status = 1;
    }
    qore_cleanup();
    if (!status) {
        std::printf("PASS: %u checks\n", checks);
    }
    return status;
}
